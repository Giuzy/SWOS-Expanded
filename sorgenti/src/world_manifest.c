#include "world_manifest.h"
#include "world.h"
#include "mjson.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char s_file[256][96];
static WorldManifestCountry s_country[WORLD_MANIFEST_COUNTRIES];
static uint32_t s_ncountry;

uint32_t WorldManifest_CountryCount(void) { return World_Current() == WORLD_2627 ? s_ncountry : 0; }
const WorldManifestCountry *WorldManifest_Country(uint32_t i)
{
    return i < WorldManifest_CountryCount() ? &s_country[i] : NULL;
}
int WorldManifest_HasFifa(const char *fifa)
{
    for (uint32_t i = 0; fifa && i < WorldManifest_CountryCount(); ++i)
        if (!strcmp(s_country[i].fifa, fifa))
            return 1;
    return 0;
}

/* "display", "fifa", "region", "confed", "divisions":[{"name","clubs"}] of a country's own file; all or nothing */
static void parse_country(const char *o, int len, uint8_t number)
{
    WorldManifestCountry c;
    const char *a;
    int al, pos, vo, vl, vt, ko, kl;
    double region = 0, confed = -1, clubs;
    memset(&c, 0, sizeof c);
    c.number = number;
    if (s_ncountry >= WORLD_MANIFEST_COUNTRIES ||
        !mjson_get_string(o, len, "$.display", c.name, (int)sizeof c.name) || !c.name[0] ||
        !mjson_get_string(o, len, "$.fifa", c.fifa, (int)sizeof c.fifa) ||
        !mjson_get_number(o, len, "$.region", &region) || region < 80 || region > 85 ||
        !mjson_get_number(o, len, "$.confed", &confed) || confed < 0 || confed > 5 ||
        mjson_find(o, len, "$.divisions", &a, &al) != MJSON_TOK_ARRAY)
        return;
    c.region = (uint8_t)region;
    c.confed = (uint8_t)confed;
    for (pos = 0; (pos = mjson_next(a, al, pos, &ko, &kl, &vo, &vl, &vt)) != 0;) {
        if (c.ndivisions >= WORLD_MANIFEST_DIVISIONS || vt != MJSON_TOK_OBJECT ||
            !mjson_get_string(a + vo, vl, "$.name", c.division[c.ndivisions], (int)sizeof c.division[0]) ||
            !mjson_get_number(a + vo, vl, "$.clubs", &clubs) || clubs < 2 || clubs > 64)
            return;
        {
            double id = 0;
            if (mjson_get_number(a + vo, vl, "$.competition", &id) && id > 0 && id < 4294967295.0)
                c.competition[c.ndivisions] = (uint32_t)id;
        }
        c.clubs[c.ndivisions++] = (uint8_t)clubs;
    }
    if (c.ndivisions)
        s_country[s_ncountry++] = c;
}
typedef struct { uint32_t from, to, seq; } Alias;
static Alias *s_alias;
static uint32_t s_nalias, s_calias;

void WorldManifest_Reset(void)
{
    memset(s_file, 0, sizeof s_file);
    s_ncountry = 0;
    free(s_alias);
    s_alias = NULL;
    s_nalias = s_calias = 0;
}

const char *WorldManifest_TeamFile(uint8_t number)
{
    return s_file[number][0] && World_Current() == WORLD_2627 ? s_file[number] : NULL;
}

uint32_t WorldManifest_AliasCount(void) { return s_nalias; }

uint32_t WorldManifest_DivisionCompetition(uint8_t country, uint16_t division)
{
    if (World_Current() != WORLD_2627)
        return 0;
    for (uint32_t i = 0; i < s_ncountry; ++i)
        if (s_country[i].number == country)
            return division < s_country[i].ndivisions ? s_country[i].competition[division] : 0;
    return 0;
}

int WorldManifest_IsDivisionCompetition(uint32_t def_id)
{
    if (!def_id || World_Current() != WORLD_2627)
        return 0;
    for (uint32_t i = 0; i < s_ncountry; ++i)
        for (uint32_t d = 0; d < s_country[i].ndivisions; ++d)
            if (s_country[i].competition[d] == def_id)
                return 1;
    return 0;
}

static int alias_cmp(const void *a, const void *b)
{
    const Alias *x = (const Alias *)a, *y = (const Alias *)b;
    if (x->from != y->from)
        return x->from < y->from ? -1 : 1;
    return x->seq < y->seq ? -1 : x->seq > y->seq;       /* the file's order breaks ties: the FIRST entry wins */
}

static int alias_find_cmp(const void *a, const void *b)      /* by source only (sources are unique once validated) */
{
    const uint32_t x = ((const Alias *)a)->from, y = ((const Alias *)b)->from;
    return x < y ? -1 : x > y;
}

uint32_t WorldManifest_AliasOf(uint32_t key)
{
    Alias q = {key, 0, 0}, *f;
    if (!s_nalias)
        return 0;
    f = (Alias *)bsearch(&q, s_alias, s_nalias, sizeof *s_alias, alias_find_cmp);
    return f ? f->to : 0;
}

static int parse_key(const char *s, uint32_t *out)    /* "country:ordinal+1" -> country<<16 | ordinal+1 */
{
    unsigned c, o;
    char tail;
    if (sscanf(s, "%u:%u%c", &c, &o, &tail) != 2 || c > 255 || o < 1 || o > 65535)
        return 0;
    *out = (uint32_t)c << 16 | o;
    return 1;
}

int WorldManifest_Apply(const char *json, int len, WorldManifestReport *report)
{
    WorldManifestReport r = {0};
    const char *arr;
    int alen, pos, vo, vl, vt, ko, kl;
    if (!json || len <= 0)
        return 0;
    if (mjson_find(json, len, "$.files", &arr, &alen) == MJSON_TOK_ARRAY) {
        for (pos = 0; (pos = mjson_next(arr, alen, pos, &ko, &kl, &vo, &vl, &vt)) != 0;) {
            double number = -1, teams = 0, country = -1;
            char file[96] = "";
            const char *o = arr + vo;
            if (vt != MJSON_TOK_OBJECT)
                continue;
            if (!mjson_get_number(o, vl, "$.number", &number) || number < 0 || number > 255 ||
                !mjson_get_number(o, vl, "$.teams", &teams) || teams < 1 || teams > 256 ||
                !mjson_get_string(o, vl, "$.file", file, (int)sizeof file) || !file[0] ||
                strstr(file, "..") || file[0] == '/' || strchr(file, 92)) {
                ++r.refused;
                continue;
            }
            if (!mjson_get_number(o, vl, "$.country", &country))
                country = number;
            if (country < 0 || country > 255 || WorldManifest_TeamFile((uint8_t)number)) {
                ++r.refused;                       /* a number is registered once */
                continue;
            }
            if ((int)country == (int)number ? World_ExtRegister((uint8_t)number, (uint16_t)teams)
                                            : World_SegRegister((uint8_t)country, (uint8_t)number, (uint16_t)teams)) {
                snprintf(s_file[(int)number], sizeof s_file[0], "%s", file);
                if ((int)country == (int)number)
                    parse_country(o, vl, (uint8_t)number);
                if ((int)country == (int)number) ++r.files; else ++r.segments;
            } else
                ++r.refused;
        }
    }
    if (mjson_find(json, len, "$.aliases", &arr, &alen) == MJSON_TOK_ARRAY) {
        const uint32_t base = s_nalias;
        for (pos = 0; (pos = mjson_next(arr, alen, pos, &ko, &kl, &vo, &vl, &vt)) != 0;) {
            char a[24] = "", b[24] = "";
            uint32_t from, to;
            if (vt != MJSON_TOK_OBJECT)
                continue;
            if (!mjson_get_string(arr + vo, vl, "$.from", a, (int)sizeof a) ||
                !mjson_get_string(arr + vo, vl, "$.to", b, (int)sizeof b) ||
                !parse_key(a, &from) || !parse_key(b, &to) || from == to) {
                ++r.alias_refused;
                continue;
            }
            if (s_nalias == s_calias) {
                Alias *n = (Alias *)realloc(s_alias, (size_t)(s_calias ? s_calias * 2u : 64u) * sizeof *n);
                if (!n) {
                    ++r.alias_refused;
                    continue;
                }
                s_alias = n;
                s_calias = s_calias ? s_calias * 2u : 64u;
            }
            s_alias[s_nalias].from = from;
            s_alias[s_nalias].to = to;
            s_alias[s_nalias].seq = s_nalias;
            ++s_nalias;
        }
        /* one sort, then the identity rules in O(n log n): a club is the source of ONE alias (the first), a target
         * is never itself a source (no chain, no loop). Refused entries are dropped; the rest stays. */
        qsort(s_alias, s_nalias, sizeof *s_alias, alias_cmp);
        {
            uint32_t i, keep = 0;
            for (i = 0; i < s_nalias; ++i) {
                const int dup = keep && s_alias[keep - 1].from == s_alias[i].from;
                if (dup) {
                    ++r.alias_refused;
                    continue;
                }
                s_alias[keep++] = s_alias[i];
            }
            s_nalias = keep;
            {   /* flag first (the table stays sorted for the lookups), compact after */
                uint8_t *bad = (uint8_t *)calloc(s_nalias ? s_nalias : 1u, 1u);
                if (!bad) {
                    s_nalias = base < s_nalias ? base : s_nalias;       /* cannot validate: apply none of this call */
                    ++r.alias_refused;
                } else {
                    for (i = 0; i < s_nalias; ++i)
                        if (WorldManifest_AliasOf(s_alias[i].to)) {      /* its target is an alias source: chain/loop */
                            bad[i] = 1;
                            ++r.alias_refused;
                        }
                    for (i = 0, keep = 0; i < s_nalias; ++i)
                        if (!bad[i])
                            s_alias[keep++] = s_alias[i];
                    s_nalias = keep;
                    free(bad);
                }
            }
        }
        r.aliases = (uint16_t)(s_nalias - (base <= s_nalias ? base : s_nalias));
    }
    if (report)
        *report = r;
    return !r.refused && !r.alias_refused;
}
